// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#include "esp_tensor_backend.hpp"

#include "sdkconfig.h"

#if defined(CONFIG_IDF_TARGET_ESP32S3) || defined(CONFIG_IDF_TARGET_ESP32P4) ||                    \
    defined(CONFIG_IDF_TARGET_ESP32S31)
#include "dsps_dotprod.h"
#include "esp_err.h"
#include "esp_nn.h"
#endif

#if defined(CONFIG_IDF_TARGET_ESP32S3)
#include "dsps_add.h"

extern "C" std::int64_t esp_tensor_dot_s16_raw_esp32s3(const std::int16_t* lhs,
                                                       const std::int16_t* rhs, int len);
#endif

namespace esp::tensor::detail::backend {

#if defined(CONFIG_IDF_TARGET_ESP32S3) || defined(CONFIG_IDF_TARGET_ESP32P4) ||                    \
    defined(CONFIG_IDF_TARGET_ESP32S31)

void add_affine_s8(const std::int8_t* lhs, const std::int8_t* rhs, std::int8_t* out,
                   const std::size_t size, const affine_add_s8_params& params) noexcept {
    ::esp_nn_add_elementwise_s8(
        lhs, rhs, params.lhs_input_offset, params.rhs_input_offset, params.lhs_multiplier,
        params.rhs_multiplier, params.lhs_input_shift, params.rhs_input_shift, params.left_shift,
        out, params.out_zero_point, params.out_multiplier, params.out_shift, params.activation_min,
        params.activation_max, static_cast<std::int32_t>(size));
}

bool dot_f32(const float* lhs, const float* rhs, float* out, const std::size_t size) noexcept {
    return ::dsps_dotprod_f32(lhs, rhs, out, static_cast<int>(size)) == ESP_OK;
}

#endif

#if defined(CONFIG_IDF_TARGET_ESP32S3)

void add_s8_esp32s3(const std::int8_t* lhs, const std::int8_t* rhs, std::int8_t* out,
                    const std::size_t size) noexcept {
    ::dsps_add_s8_aes3(lhs, rhs, out, static_cast<int>(size), 1, 1, 1, 0);
}

void add_s16_esp32s3(const std::int16_t* lhs, const std::int16_t* rhs, std::int16_t* out,
                     const std::size_t size) noexcept {
    ::dsps_add_s16_aes3(lhs, rhs, out, static_cast<int>(size), 1, 1, 1, 0);
}

std::int32_t dot_s8_esp32s3(const std::int8_t* lhs, const std::int8_t* rhs,
                            const std::size_t size) noexcept {
    auto result = std::int32_t{};
    ::dsps_dp_s8(lhs, rhs, &result, static_cast<int>(size));
    return result;
}

std::int64_t dot_s16_esp32s3(const std::int16_t* lhs, const std::int16_t* rhs,
                             const std::size_t size) noexcept {
    return ::esp_tensor_dot_s16_raw_esp32s3(lhs, rhs, static_cast<int>(size));
}

#endif

} // namespace esp::tensor::detail::backend
