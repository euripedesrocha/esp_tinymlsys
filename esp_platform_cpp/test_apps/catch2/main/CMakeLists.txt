set(native_sources "test_event_registration.cpp" "test_target.cpp")
if((CONFIG_PLATFORM_TEST_EMULATOR OR CONFIG_PLATFORM_TEST_HARDWARE)
        AND (NOT CONFIG_SOC_GPTIMER_SUPPORTED OR CONFIG_GPTIMER_ISR_CACHE_SAFE))
    message(FATAL_ERROR
        "Native platform tests require GPTimer support with CONFIG_GPTIMER_ISR_CACHE_SAFE disabled")
endif()
if(CONFIG_SOC_I2C_SUPPORTED)
    list(APPEND native_sources "test_i2c.cpp")
endif()
list(APPEND native_sources "test_gptimer.cpp")
idf_component_register(SRCS "test_main.cpp" ${native_sources} INCLUDE_DIRS "." WHOLE_ARCHIVE
    PRIV_REQUIRES console esp_platform_cpp esp_event_cpp esp_gptimer_cpp esp_i2c_cpp
        esp_freertos_cpp freertos esp_timer)
