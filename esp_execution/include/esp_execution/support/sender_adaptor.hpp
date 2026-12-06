// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <concepts>
#include <functional>
#include <type_traits>
#include <utility>

#include "esp_execution/concepts.hpp"
#include "esp_execution/sender_adaptor.hpp"
#include "esp_execution/support/meta.hpp"

namespace esp::execution::support {

template <movable_value BoundCallable>
class sender_adaptor_binding
    : public sender_adaptor_closure<sender_adaptor_binding<BoundCallable>> {
public:
    constexpr explicit sender_adaptor_binding(BoundCallable callable) noexcept(
        std::is_nothrow_move_constructible_v<BoundCallable>)
        : callable_(std::move(callable)) {}

    constexpr decltype(auto) operator()(this auto&& self, sender auto&& sender) noexcept(
        std::is_nothrow_invocable_v<decltype(std::forward_like<decltype(self)>(self.callable_)),
                                    decltype(sender)>)
        requires std::invocable<decltype(std::forward_like<decltype(self)>(self.callable_)),
                                decltype(sender)>
    {
        return std::invoke(std::forward_like<decltype(self)>(self.callable_),
                           std::forward<decltype(sender)>(sender));
    }

private:
    BoundCallable callable_;
};

} // namespace esp::execution::support
