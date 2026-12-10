idf_component_register(
    SRCS
        "test_main.cpp"
        "test_tensor_view.cpp"
        "test_tensor.cpp"
        "test_tensor_shape.cpp"
        "test_tensor_arith_affine.cpp"
        "test_tensor_arith_fixed_point.cpp"
        "test_tensor_dot.cpp"
        "test_tensor_ops.cpp"
        "test_tensor_requantize.cpp"
    INCLUDE_DIRS "."
    WHOLE_ARCHIVE
    PRIV_REQUIRES
        console
        esp_tensor
)

if(IDF_TARGET STREQUAL "linux")
    target_link_libraries(${COMPONENT_LIB} PRIVATE rapidcheck)
endif()

set(tensor_include_dir "${CMAKE_CURRENT_LIST_DIR}/../../../include")
set(tensor_headers
    "esp_tensor.hpp"
    "esp_tensor_arith.hpp"
    "esp_tensor_arith_affine.hpp"
    "esp_tensor_arith_fixed_point.hpp"
    "esp_tensor_backend.hpp"
    "esp_tensor_concepts.hpp"
    "esp_tensor_domain.hpp"
    "esp_tensor_domain_concepts.hpp"
    "esp_tensor_hal.hpp"
    "esp_tensor_linear_algebra.hpp"
    "esp_tensor_linear_algebra_fixed_point.hpp"
    "esp_tensor_mdspan_compat.hpp"
    "esp_tensor_numeric.hpp"
    "esp_tensor_ops.hpp"
    "esp_tensor_ops_affine.hpp"
    "esp_tensor_ops_fixed_point.hpp"
    "esp_tensor_quantization_fixed_point.hpp"
    "esp_tensor_shape.hpp"
    "esp_tensor_view.hpp"
)

set(tensor_verified_headers)
foreach(header IN LISTS tensor_headers)
    list(APPEND tensor_verified_headers "${tensor_include_dir}/${header}")
endforeach()

add_library(esp_tensor_header_check INTERFACE)
target_link_libraries(esp_tensor_header_check INTERFACE idf::esp_tensor)
target_sources(esp_tensor_header_check
    INTERFACE
        FILE_SET HEADERS
        BASE_DIRS "${tensor_include_dir}"
        FILES ${tensor_verified_headers}
)
