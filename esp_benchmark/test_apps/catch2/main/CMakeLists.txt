idf_component_register(
    SRCS
        "test_main.cpp"
        "test_benchmark.cpp"
    INCLUDE_DIRS "."
    WHOLE_ARCHIVE
    PRIV_REQUIRES
        catch2
        console
        esp_benchmark
)

set(benchmark_include_dir "${CMAKE_CURRENT_LIST_DIR}/../../../include")
add_library(esp_benchmark_header_check INTERFACE)
target_link_libraries(esp_benchmark_header_check INTERFACE idf::esp_benchmark)
target_sources(esp_benchmark_header_check
    INTERFACE
        FILE_SET HEADERS
        BASE_DIRS "${benchmark_include_dir}"
        FILES
            "${benchmark_include_dir}/esp_benchmark.hpp"
)
