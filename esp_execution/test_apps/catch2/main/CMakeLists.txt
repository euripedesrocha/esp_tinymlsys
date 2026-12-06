set(portable_sources
    "test_execution.cpp"
    "test_exception_handling.cpp"
    "test_value_types.cpp"
    "test_control_flow.cpp"
    "test_let.cpp"
    "test_scheduler.cpp"
    "test_continues_on.cpp"
    "test_starts_on.cpp"
    "test_affine.cpp"
    "test_as_awaitable.cpp"
    "test_task.cpp"
)
set(extension_sources
    "ext/test_callback_sender.cpp"
    "ext/test_expected.cpp"
    "ext/test_sequence.cpp"
    "ext/test_async_generator.cpp"
    "ext/test_isr_latch.cpp"
    "ext/test_repeat.cpp"
    "ext/test_repeat_n.cpp"
    "ext/test_repeat_until.cpp"
    "ext/test_io_concepts.cpp"
    "ext/test_io_primitives.cpp"
    "ext/test_io_environment.cpp"
    "ext/test_io_operation_environment.cpp"
    "ext/test_io_operations.cpp"
    "ext/test_io_composition.cpp"
    "ext/test_io_transport.cpp"
)
set(freertos_sources
    "test_freertos_wait.cpp"
    "test_freertos_task_context.cpp"
    "test_freertos_task_context_integration.cpp"
)
set(peripheral_sources)
set(peripheral_dependencies)
if(CONFIG_SOC_GPTIMER_SUPPORTED AND NOT CONFIG_GPTIMER_ISR_CACHE_SAFE)
    list(APPEND peripheral_sources "test_idf_gptimer_sender.cpp")
endif()
if(NOT IDF_TARGET STREQUAL "linux")
    list(APPEND peripheral_dependencies esp_timer)
endif()
if(IDF_TARGET STREQUAL "esp32s3" AND NOT CONFIG_GPTIMER_ISR_CACHE_SAFE)
    list(APPEND peripheral_sources "test_idf_gptimer_wait.cpp" "test_interrupt_scheduler.cpp"
        "test_idf_periodic_sources.cpp")
    list(APPEND peripheral_dependencies esp_driver_gptimer esp_timer esp_system)
endif()
if(IDF_TARGET STREQUAL "esp32s3" AND NOT CONFIG_I2C_ISR_IRAM_SAFE)
    list(APPEND peripheral_sources "test_idf_i2c_endpoint.cpp")
endif()
if(IDF_TARGET STREQUAL "linux")
    list(APPEND peripheral_sources "test_i2c_callback_faults.cpp" "test_idf_gptimer_host.cpp"
        "../../../i2c_endpoint.cpp" "../../../gptimer_sender.cpp")
    list(APPEND peripheral_dependencies esp_platform_cpp)
endif()
idf_component_register(
    SRCS
        "test_main.cpp"
        ${portable_sources}
        ${extension_sources}
        ${freertos_sources}
        ${peripheral_sources}
    INCLUDE_DIRS
        "."
    WHOLE_ARCHIVE
    PRIV_REQUIRES
        console
        esp_execution
        esp_freertos_cpp
        esp_execution_test_support
        esp_freertos_cpp_test_support
        freertos
        ${peripheral_dependencies}
)

if(IDF_TARGET STREQUAL "linux")
    target_link_libraries(${COMPONENT_LIB} PRIVATE mimicpp::mimicpp rapidcheck)
endif()
