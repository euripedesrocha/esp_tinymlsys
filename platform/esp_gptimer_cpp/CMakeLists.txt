idf_build_get_property(gptimer_target IDF_TARGET)

set(gptimer_sources)
if((CONFIG_SOC_GPTIMER_SUPPORTED OR gptimer_target STREQUAL "linux")
        AND NOT CONFIG_GPTIMER_ISR_CACHE_SAFE)
    list(APPEND gptimer_sources "gptimer.cpp")
endif()

idf_component_register(
    SRCS ${gptimer_sources}
    INCLUDE_DIRS "include"
    REQUIRES esp_platform_cpp esp_driver_gptimer
    PRIV_REQUIRES esp_hal_timg
)

if(NOT CONFIG_COMPILER_CXX_EXCEPTIONS)
    message(FATAL_ERROR "esp_gptimer_cpp requires CONFIG_COMPILER_CXX_EXCEPTIONS=y")
endif()
