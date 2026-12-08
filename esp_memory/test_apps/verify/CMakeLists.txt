cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(MINIMAL_BUILD ON)
project(esp_memory_verify)

foreach(verify_target __idf_esp_memory __idf_main)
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
