idf_component_register(
    SRCS "esp_tensor_dot_s16_esp32s3.S"
    INCLUDE_DIRS "include"
    REQUIRES esp_contracts esp-nn esp-dsp
)

if(NOT CONFIG_COMPILER_CXX_EXCEPTIONS)
    message(FATAL_ERROR "esp_tensor requires CONFIG_COMPILER_CXX_EXCEPTIONS=y")
endif()

if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    include(${CMAKE_CURRENT_LIST_DIR}/cmake/cpm.cmake)
    include(${CMAKE_CURRENT_LIST_DIR}/cmake/mdspan.cmake)
    target_link_libraries(${COMPONENT_LIB} PUBLIC esp_tensor::mdspan)
endif()
