idf_build_get_property(platform_target IDF_TARGET)

set(platform_requires esp_contracts log)
if(NOT platform_target STREQUAL "linux")
    list(APPEND platform_requires soc)
endif()

idf_component_register(
    SRCS "error.cpp"
    INCLUDE_DIRS "include"
    REQUIRES ${platform_requires}
)

if(NOT CONFIG_COMPILER_CXX_EXCEPTIONS)
    message(FATAL_ERROR "esp_platform_cpp resource creation requires CONFIG_COMPILER_CXX_EXCEPTIONS=y")
endif()
