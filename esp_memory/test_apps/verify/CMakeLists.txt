cmake_minimum_required(VERSION 3.22)

include($ENV{IDF_PATH}/tools/cmakev2/idf.cmake)
project(esp_memory_verify C CXX ASM)
idf_project_default()

foreach(verify_component esp_memory main)
    idf_component_get_property(verify_target ${verify_component} COMPONENT_TARGET)
    if(TARGET ${verify_target} AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(
            ${verify_target}
            PRIVATE
                -Wall
                -Wextra
                -Wconversion
                -Wsign-conversion
                -Wshadow
                -Wformat=2
                -Wnull-dereference
                -Wdouble-promotion
                -Wimplicit-fallthrough
                -Werror
        )
    endif()

    if(TARGET ${verify_target} AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        target_compile_options(
            ${verify_target}
            PRIVATE
                -Wcast-align=strict
                -Wduplicated-cond
                -Wduplicated-branches
                -Wlogical-op
                -Wuseless-cast
                -Wzero-as-null-pointer-constant
        )
    endif()
endforeach()
