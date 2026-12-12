idf_build_get_property(tensor_target IDF_TARGET)

set(tensor_sources "esp_tensor_backend.cpp")
if(tensor_target STREQUAL "esp32s3")
    list(APPEND tensor_sources "esp_tensor_dot_s16_esp32s3.S")
endif()

set(tensor_priv_requires)
if(NOT tensor_target STREQUAL "linux")
    list(APPEND tensor_priv_requires esp-nn esp-dsp)
endif()

idf_component_register(
    SRCS ${tensor_sources}
    INCLUDE_DIRS "include"
    REQUIRES esp_contracts esp_platform_cpp
    PRIV_REQUIRES ${tensor_priv_requires}
)

if(NOT CONFIG_COMPILER_CXX_EXCEPTIONS)
    message(FATAL_ERROR "esp_tensor requires CONFIG_COMPILER_CXX_EXCEPTIONS=y")
endif()

if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    include(${CMAKE_CURRENT_LIST_DIR}/cmake/cpm.cmake)
    include(${CMAKE_CURRENT_LIST_DIR}/cmake/mdspan.cmake)
    target_link_libraries(${COMPONENT_LIB} PUBLIC esp_tensor::mdspan)
endif()
