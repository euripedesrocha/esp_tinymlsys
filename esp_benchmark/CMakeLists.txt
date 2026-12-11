idf_build_get_property(benchmark_target IDF_TARGET)

set(benchmark_requires esp_contracts esp_platform_cpp esp_hw_support esp_timer)
set(benchmark_priv_requires)
if(NOT benchmark_target STREQUAL "linux")
    list(APPEND benchmark_priv_requires freertos)
endif()

idf_component_register(
    SRCS "esp_benchmark.cpp"
    INCLUDE_DIRS "include"
    REQUIRES ${benchmark_requires}
    PRIV_REQUIRES ${benchmark_priv_requires}
)

if(NOT CONFIG_COMPILER_CXX_EXCEPTIONS)
    message(FATAL_ERROR "esp_benchmark requires CONFIG_COMPILER_CXX_EXCEPTIONS=y")
endif()

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_compile_options(
        ${COMPONENT_LIB}
        PRIVATE
            -Wconversion
            -Wsign-conversion
            -Warith-conversion
            -Wshadow
            -Wformat=2
            -Wnull-dereference
            -Wdouble-promotion
            -Wimplicit-fallthrough
            -Wcast-qual
    )
endif()
