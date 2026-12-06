// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <concepts>
#include <type_traits>
#include <utility>

#include "esp_execution/concepts.hpp"

namespace esp::execution {

template <class Derived> struct sender_adaptor_closure {};

namespace detail {

template <class Type>
concept sender_adaptor_closure_type =
    std::derived_from<std::remove_cvref_t<Type>,
                      sender_adaptor_closure<std::remove_cvref_t<Type>>> &&
    (!sender<Type>);

template <class Closure, class Sender>
concept adaptor_closure_for =
    sender_adaptor_closure_type<Closure> && requires(Closure&& closure, Sender&& sender) {
        { std::forward<Closure>(closure)(std::forward<Sender>(sender)) } -> esp::execution::sender;
    };

} // namespace detail

constexpr decltype(auto) operator|(sender auto&& sender,
                                   detail::adaptor_closure_for<decltype(sender)> auto&& closure) {
    return std::forward<decltype(closure)>(closure)(std::forward<decltype(sender)>(sender));
}

} // namespace esp::execution
