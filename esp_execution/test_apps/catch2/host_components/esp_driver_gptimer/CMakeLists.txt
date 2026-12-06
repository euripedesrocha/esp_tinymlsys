# SPDX-FileCopyrightText: 2026 Euripedes Rocha
# SPDX-License-Identifier: Apache-2.0

idf_component_get_property(original_component_dir esp_driver_gptimer COMPONENT_OVERRIDEN_DIR)

idf_component_register(
    SRCS "forward.cpp"
    INCLUDE_DIRS "include" "${original_component_dir}/include"
    REQUIRES esp_hal_timg esp_common freertos
)
target_link_libraries(${COMPONENT_LIB} PUBLIC mimicpp::mimicpp)
target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_26)
target_compile_options(${COMPONENT_LIB} PUBLIC
    $<$<COMPILE_LANGUAGE:CXX>:-fcontracts>
    $<$<COMPILE_LANGUAGE:CXX>:-freflection>
)
target_compile_definitions(${COMPONENT_LIB} PUBLIC GPTIMER_CLK_SRC_DEFAULT=0)
