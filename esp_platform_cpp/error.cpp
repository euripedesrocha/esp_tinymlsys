// SPDX-License-Identifier: Apache-2.0
#include "esp_platform_cpp/error.hpp"
#include <string>

namespace esp::platform {
namespace {
class error_category final : public std::error_category {
public:
    auto name() const noexcept -> const char* override { return "esp-idf"; }
    auto message(int error) const -> std::string override { return esp_err_to_name(error); }
};
} // namespace

auto idf_category() noexcept -> const std::error_category& {
    static const error_category category;
    return category;
}
auto make_error_code(esp_err_t error) noexcept -> std::error_code {
    return {error, idf_category()};
}
} // namespace esp::platform
