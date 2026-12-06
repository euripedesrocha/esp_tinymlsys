cmake_minimum_required(VERSION 3.24)

set(CMAKE_VERIFY_INTERFACE_HEADER_SETS ON)

set(EXTRA_COMPONENT_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/../common/esp_execution_test_support"
    "${CMAKE_CURRENT_LIST_DIR}/../../../esp_freertos_cpp/test_apps/common/esp_freertos_cpp_test_support"
)
if(IDF_TARGET STREQUAL "linux")
    include(${CMAKE_CURRENT_LIST_DIR}/cmake/cpm.cmake)
    CPMAddPackage(NAME mimicpp GITHUB_REPOSITORY DNKpp/mimicpp
        GIT_TAG 6e0bc4172a6a130e769ae4821707bee906753618
        OPTIONS "MIMICPP_BUILD_TESTS OFF" "MIMICPP_BUILD_EXAMPLES OFF"
                "MIMICPP_INSTALL OFF" "MIMICPP_CONFIG_STACKTRACE off")
    CPMAddPackage(NAME rapidcheck GITHUB_REPOSITORY emil-e/rapidcheck
        GIT_TAG 2c3c4365aca21ef4e612768fdc95b1ce8b39a651
        OPTIONS "RC_ENABLE_TESTS OFF" "RC_ENABLE_EXAMPLES OFF"
                "RC_ENABLE_CATCH OFF" "RC_ENABLE_GTEST OFF"
                "RC_INSTALL_ALL_EXTRAS OFF")
    list(APPEND EXTRA_COMPONENT_DIRS
        "${CMAKE_CURRENT_LIST_DIR}/host_components/esp_driver_i2c"
        "${CMAKE_CURRENT_LIST_DIR}/host_components/esp_driver_gptimer"
        "${CMAKE_CURRENT_LIST_DIR}/host_components/esp_event"
        "${CMAKE_CURRENT_LIST_DIR}/host_components/esp_hal_timg")
endif()
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(MINIMAL_BUILD ON)
project(esp_execution_catch2_tests)
