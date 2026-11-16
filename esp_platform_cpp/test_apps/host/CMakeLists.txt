# SPDX-FileCopyrightText: 2026 Euripedes Rocha
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.22)

include(${CMAKE_CURRENT_LIST_DIR}/cmake/cpm.cmake)
CPMAddPackage(
    NAME mimicpp
    GITHUB_REPOSITORY DNKpp/mimicpp
    GIT_TAG 6e0bc4172a6a130e769ae4821707bee906753618
    OPTIONS
        "MIMICPP_BUILD_TESTS OFF"
        "MIMICPP_BUILD_EXAMPLES OFF"
        "MIMICPP_INSTALL OFF"
        "MIMICPP_CONFIG_STACKTRACE off"
)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(MINIMAL_BUILD ON)
project(esp_platform_cpp_host_tests)
