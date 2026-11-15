set(platform_sources "error.cpp" "event.cpp")
if(CONFIG_SOC_I2C_SUPPORTED)
    list(APPEND platform_sources "i2c.cpp")
endif()
if(CONFIG_SOC_GPTIMER_SUPPORTED AND NOT CONFIG_GPTIMER_ISR_CACHE_SAFE)
    list(APPEND platform_sources "gptimer.cpp")
endif()
# Dependencies are discovered before CONFIG_SOC_* values are loaded.
idf_component_register(SRCS ${platform_sources} INCLUDE_DIRS "include"
    REQUIRES freertos esp_freertos_cpp esp_event esp_driver_i2c esp_driver_gptimer esp_system
    PRIV_REQUIRES esp_hal_timg)
if(NOT CONFIG_COMPILER_CXX_EXCEPTIONS)
    message(FATAL_ERROR "esp_platform_cpp event wrappers require CONFIG_COMPILER_CXX_EXCEPTIONS=y")
endif()
target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_26)
target_compile_options(${COMPONENT_LIB} PUBLIC $<$<COMPILE_LANGUAGE:CXX>:-fcontracts>)
