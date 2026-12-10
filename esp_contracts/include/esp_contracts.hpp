// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <array>
#include <contracts>
#include <cstddef>
#include <meta>
#include <span>
#include <string_view>
#include <utility>

namespace esp::contracts {

namespace detail {

template <class Enum, std::size_t... Indices>
consteval auto enum_entries(std::index_sequence<Indices...> /*unused*/) {
    auto enumerators = std::meta::enumerators_of(^^Enum);
    return std::array{
        std::pair{std::meta::extract<Enum>(enumerators[Indices]),
                  std::meta::identifier_of(enumerators[Indices])}...,
    };
}

template <class Enum>
inline constexpr auto enum_entries_v =
    enum_entries<Enum>(std::make_index_sequence<std::meta::enumerators_of(^^Enum).size()>{});

} // namespace detail

[[nodiscard]] constexpr std::string_view enum_name(auto value) noexcept {
    using Enum = decltype(value);
    for (const auto& [candidate, name] : detail::enum_entries_v<Enum>) {
        if (candidate == value) {
            return name;
        }
    }
    return "unknown";
}

[[nodiscard]] std::string_view
format_violation(std::span<char> buffer,
                 const std::contracts::contract_violation& violation) noexcept;

void log_violation(const std::contracts::contract_violation& violation,
                   const char* tag = "esp_contracts") noexcept;

void default_handle_violation(const std::contracts::contract_violation& violation,
                              const char* tag = "esp_contracts") noexcept;

} // namespace esp::contracts
