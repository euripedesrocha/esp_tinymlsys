// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <concepts>
#include <functional>
#include <type_traits>
#include <utility>

#include "esp_execution/concepts.hpp"
#include "esp_execution/environment.hpp"
#include "esp_execution/sender_adaptor.hpp"
#include "esp_execution/support/basic_sender.hpp"
#include "esp_execution/support/environment.hpp"
#include "esp_execution/support/meta.hpp"
#include "esp_execution/support/sender_adaptor.hpp"

namespace esp::execution {

// C++26 [exec.write.env]: augments a child sender's receiver environment with additional queries.
struct write_env_t {
    constexpr auto operator()(sender auto&& source, support::movable_value auto&& injected) const
        noexcept(
            std::is_nothrow_constructible_v<std::decay_t<decltype(source)>, decltype(source)> &&
            std::is_nothrow_constructible_v<std::decay_t<decltype(injected)>, decltype(injected)>)
        requires std::destructible<std::decay_t<decltype(injected)>>
    {
        return support::make_sender(*this, std::forward<decltype(injected)>(injected),
                                    std::forward<decltype(source)>(source));
    }

    constexpr auto operator()(support::movable_value auto&& injected) const noexcept(
        std::is_nothrow_constructible_v<std::decay_t<decltype(injected)>, decltype(injected)>)
        requires std::destructible<std::decay_t<decltype(injected)>>
    {
        return support::sender_adaptor_binding{
            std::bind_back(*this, std::forward<decltype(injected)>(injected))};
    }
};

inline constexpr write_env_t write_env{};

template <class Sndr, class... OuterEnv>
struct support::completion_signatures_for_impl<write_env_t, Sndr, OuterEnv...> {
    static consteval auto get() {
        using injected_t = std::remove_cvref_t<support::data_of_t<Sndr>>;
        using child_t = support::child_type<Sndr>;
        if constexpr (sizeof...(OuterEnv) == 0) {
            using local_env = env<const injected_t&>;
            if constexpr (sender_in<child_t, local_env>) {
                return execution::get_completion_signatures<child_t, local_env>();
            } else if constexpr (dependent_sender<child_t>) {
                throw dependent_sender_error{};
            } else {
                throw invalid_completion_signatures_error{};
            }
        } else {
            using child_env = env<const injected_t&, support::fwd_env_of_t<OuterEnv>...>;
            if constexpr (sender_in<child_t, child_env>) {
                return execution::get_completion_signatures<child_t, child_env>();
            } else {
                throw invalid_completion_signatures_error{};
            }
        }
    }
};

template <> struct support::impls_for<write_env_t> : support::default_impls {
    static constexpr auto get_env = [](auto, const auto& state, const auto& rcvr) noexcept {
        return env{std::cref(state), support::fwd_env_of(rcvr)};
    };
};

} // namespace esp::execution
