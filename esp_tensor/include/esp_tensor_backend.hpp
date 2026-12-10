// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstddef>
#include <cstdint>

namespace esp::tensor::detail::backend {

struct affine_add_s8_params {
    std::int32_t lhs_input_offset = 0;
    std::int32_t rhs_input_offset = 0;
    std::int32_t lhs_multiplier = 0;
    std::int32_t rhs_multiplier = 0;
    int lhs_input_shift = 0;
    int rhs_input_shift = 0;
    int left_shift = 0;
    std::int32_t out_zero_point = 0;
    std::int32_t out_multiplier = 0;
    int out_shift = 0;
    std::int32_t activation_min = 0;
    std::int32_t activation_max = 0;
};

void add_affine_s8(const std::int8_t* lhs, const std::int8_t* rhs, std::int8_t* out,
                   std::size_t size, const affine_add_s8_params& params) noexcept;

void add_s8_esp32s3(const std::int8_t* lhs, const std::int8_t* rhs, std::int8_t* out,
                    std::size_t size) noexcept;

void add_s16_esp32s3(const std::int16_t* lhs, const std::int16_t* rhs, std::int16_t* out,
                     std::size_t size) noexcept;

[[nodiscard]] bool dot_f32(const float* lhs, const float* rhs, float* out,
                           std::size_t size) noexcept;

[[nodiscard]] std::int32_t dot_s8_esp32s3(const std::int8_t* lhs, const std::int8_t* rhs,
                                          std::size_t size) noexcept;

[[nodiscard]] std::int64_t dot_s16_esp32s3(const std::int16_t* lhs, const std::int16_t* rhs,
                                           std::size_t size) noexcept;

} // namespace esp::tensor::detail::backend
