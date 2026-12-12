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
    "test_basic_sender.cpp"
    "test_task.cpp"
    "test_sender_laws.cpp"
)
set(extension_sources
    "ext/test_async_generator.cpp"
    "ext/test_callback_sender.cpp"
    "ext/test_expected.cpp"
    "ext/test_isr_latch.cpp"
    "ext/test_repeat.cpp"
    "ext/test_sequence.cpp"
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
    list(APPEND peripheral_dependencies esp_platform_cpp esp_gptimer_cpp esp_i2c_cpp)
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

set(execution_include_dir "${CMAKE_CURRENT_LIST_DIR}/../../../include")
set(execution_core_headers
    "esp_execution.hpp"
    "esp_execution/completion_signatures.hpp"
    "esp_execution/concepts.hpp"
    "esp_execution/environment.hpp"
    "esp_execution/value_types.hpp"
    "esp_execution/completion.hpp"
    "esp_execution/operation_state.hpp"
    "esp_execution/connect.hpp"
    "esp_execution/scheduler.hpp"
    "esp_execution/sender_adaptor.hpp"
)
set(execution_algorithm_headers
    "esp_execution/just.hpp"
    "esp_execution/read_env.hpp"
    "esp_execution/write_env.hpp"
    "esp_execution/then.hpp"
    "esp_execution/let.hpp"
    "esp_execution/continues_on.hpp"
    "esp_execution/starts_on.hpp"
    "esp_execution/affine.hpp"
    "esp_execution/as_awaitable.hpp"
    "esp_execution/task.hpp"
)
set(execution_extension_headers
    "esp_execution/ext/async_generator.hpp"
    "esp_execution/ext/callback_sender.hpp"
    "esp_execution/ext/enum_flags.hpp"
    "esp_execution/ext/expected.hpp"
    "esp_execution/ext/next.hpp"
    "esp_execution/ext/repeat.hpp"
    "esp_execution/ext/sequence.hpp"
    "esp_execution/ext/io/operations.hpp"
    "esp_execution/ext/io/primitives.hpp"
)
set(execution_freertos_headers
    "esp_execution/freertos/isr_latch.hpp"
    "esp_execution/freertos/task_context.hpp"
    "esp_execution/freertos/wait.hpp"
)
set(execution_support_headers
    "esp_execution/support/allocator.hpp"
    "esp_execution/support/basic_sender.hpp"
    "esp_execution/support/completion_scheduler.hpp"
    "esp_execution/support/completion_signatures.hpp"
    "esp_execution/support/completion_storage.hpp"
    "esp_execution/support/connect.hpp"
    "esp_execution/support/coroutine.hpp"
    "esp_execution/support/environment.hpp"
    "esp_execution/support/meta.hpp"
    "esp_execution/support/operation_state.hpp"
    "esp_execution/support/operation_state_storage.hpp"
    "esp_execution/support/scheduler.hpp"
    "esp_execution/support/sender_adaptor.hpp"
)
set(execution_idf_headers)
if(NOT IDF_TARGET STREQUAL "linux")
    list(APPEND execution_idf_headers
        "esp_execution/idf/gpio_source.hpp"
        "esp_execution/idf/periodic_timer_source.hpp"
    )
endif()
if(CONFIG_SOC_GPTIMER_SUPPORTED AND NOT CONFIG_GPTIMER_ISR_CACHE_SAFE)
    list(APPEND execution_idf_headers
        "esp_execution/idf/gptimer_sender.hpp"
    )
endif()
if(CONFIG_SOC_I2C_SUPPORTED AND NOT CONFIG_I2C_ISR_IRAM_SAFE)
    list(APPEND execution_idf_headers
        "esp_execution/idf/i2c_endpoint.hpp"
    )
endif()

set(execution_verified_headers)
foreach(header IN LISTS
        execution_core_headers
        execution_algorithm_headers
        execution_extension_headers
        execution_freertos_headers
        execution_support_headers
        execution_idf_headers)
    list(APPEND execution_verified_headers "${execution_include_dir}/${header}")
endforeach()

add_library(esp_execution_header_check INTERFACE)
target_link_libraries(esp_execution_header_check INTERFACE idf::esp_execution)
target_sources(esp_execution_header_check
    INTERFACE
        FILE_SET HEADERS
        BASE_DIRS "${execution_include_dir}"
        FILES ${execution_verified_headers}
)
