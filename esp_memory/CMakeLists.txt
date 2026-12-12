idf_component_register(
    SRCS "esp_memory_resource.cpp"
    INCLUDE_DIRS "include"
    REQUIRES esp_contracts esp_platform_cpp heap
    PRIV_REQUIRES esp_hw_support log
)

if(NOT CONFIG_COMPILER_CXX_EXCEPTIONS)
    message(FATAL_ERROR "esp_memory requires CONFIG_COMPILER_CXX_EXCEPTIONS=y")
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
