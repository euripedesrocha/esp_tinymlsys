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

template <class First, class Second>
struct composed_closure : sender_adaptor_closure<composed_closure<First, Second>> {
    [[no_unique_address]] First first;
    [[no_unique_address]] Second second;

    template <class Self, sender Sender>
        requires adaptor_closure_for<decltype(std::forward_like<Self>(std::declval<First&>())),
                                     Sender> &&
                 adaptor_closure_for<decltype(std::forward_like<Self>(std::declval<Second&>())),
                                     decltype(std::forward_like<Self>(std::declval<First&>())(
                                         std::declval<Sender>()))>
    constexpr decltype(auto)
    operator()(this Self&& self, Sender&& sndr) noexcept(noexcept(std::forward_like<Self>(
        self.second)(std::forward_like<Self>(self.first)(std::forward<Sender>(sndr))))) {
        return std::forward_like<Self>(self.second)(
            std::forward_like<Self>(self.first)(std::forward<Sender>(sndr)));
    }
};

} // namespace detail

constexpr decltype(auto)
operator|(sender auto&& sender,
          detail::adaptor_closure_for<decltype(sender)> auto&&
              closure) noexcept(noexcept(std::
                                             forward<decltype(closure)>(closure)(
                                                 std::forward<decltype(sender)>(sender)))) {
    return std::forward<decltype(closure)>(closure)(std::forward<decltype(sender)>(sender));
}

constexpr auto
operator|(detail::sender_adaptor_closure_type auto&& first,
          detail::sender_adaptor_closure_type auto&&
              second) noexcept(std::is_nothrow_constructible_v<std::decay_t<decltype(first)>,
                                                               decltype(first)> &&
                               std::is_nothrow_constructible_v<std::decay_t<decltype(second)>,
                                                               decltype(second)>)
    requires std::constructible_from<std::decay_t<decltype(first)>, decltype(first)> &&
             std::constructible_from<std::decay_t<decltype(second)>, decltype(second)>
{
    return detail::composed_closure<std::decay_t<decltype(first)>, std::decay_t<decltype(second)>>{
        {}, std::forward<decltype(first)>(first), std::forward<decltype(second)>(second)};
}

} // namespace esp::execution
