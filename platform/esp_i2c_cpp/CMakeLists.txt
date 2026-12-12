idf_build_get_property(i2c_target IDF_TARGET)

set(i2c_sources)
if(CONFIG_SOC_I2C_SUPPORTED OR i2c_target STREQUAL "linux")
    list(APPEND i2c_sources "i2c.cpp")
endif()

idf_component_register(
    SRCS ${i2c_sources}
    INCLUDE_DIRS "include"
    REQUIRES esp_platform_cpp esp_driver_i2c freertos
)

if(NOT CONFIG_COMPILER_CXX_EXCEPTIONS)
    message(FATAL_ERROR "esp_i2c_cpp requires CONFIG_COMPILER_CXX_EXCEPTIONS=y")
endif()
