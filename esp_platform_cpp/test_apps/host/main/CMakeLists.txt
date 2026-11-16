# SPDX-FileCopyrightText: 2026 Euripedes Rocha
# SPDX-License-Identifier: Apache-2.0

idf_component_register(
    SRCS
        "test_main.cpp"
        "test_resource.cpp"
        "test_i2c.cpp"
        "test_gptimer.cpp"
        "test_event.cpp"
    PRIV_REQUIRES esp_platform_cpp
    WHOLE_ARCHIVE
)
target_link_libraries(${COMPONENT_LIB} PRIVATE mimicpp::mimicpp)
