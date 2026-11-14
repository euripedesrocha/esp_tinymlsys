// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <system_error>
#include <esp_err.h>

namespace esp::platform {
[[nodiscard]] auto idf_category() noexcept -> const std::error_category&;
[[nodiscard]] auto make_error_code(esp_err_t error) noexcept -> std::error_code;
} // namespace esp::platform
