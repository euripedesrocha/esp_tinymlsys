// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstddef>
#include <cstdint>

#include "esp_platform_cpp/target.hpp"

namespace esp::tensor::hal {

using target = esp::platform::target;

[[nodiscard]] consteval target active_target() { return esp::platform::active.chip; }

namespace esp32s3 {

inline constexpr std::size_t simd_alignment = 16;

} // namespace esp32s3

[[nodiscard]] bool is_aligned(const auto* pointer, const std::size_t alignment) {
    return (reinterpret_cast<std::uintptr_t>(pointer) % alignment) == 0;
}

template <class T> [[nodiscard]] consteval bool is_type_aligned(const std::size_t alignment) {
    return alignof(T) >= alignment;
}

} // namespace esp::tensor::hal
