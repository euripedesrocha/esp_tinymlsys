cmake_minimum_required(VERSION 3.24)

set(CMAKE_VERIFY_INTERFACE_HEADER_SETS ON)

if(IDF_TARGET STREQUAL "linux")
    include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/cpm.cmake)
    CPMAddPackage(NAME rapidcheck GITHUB_REPOSITORY emil-e/rapidcheck
        GIT_TAG 2c3c4365aca21ef4e612768fdc95b1ce8b39a651
        OPTIONS "RC_ENABLE_TESTS OFF" "RC_ENABLE_EXAMPLES OFF"
                "RC_ENABLE_CATCH OFF" "RC_ENABLE_GTEST OFF"
                "RC_INSTALL_ALL_EXTRAS OFF")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(MINIMAL_BUILD ON)
project(esp_tensor_catch2_tests)
