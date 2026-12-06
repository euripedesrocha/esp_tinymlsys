// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <concepts>
#include <exception>
#include <functional>
#include <type_traits>
#include <utility>

#include "esp_execution/completion.hpp"
#include "esp_execution/concepts.hpp"
#include "esp_execution/environment.hpp"
#include "esp_execution/sender_adaptor.hpp"
#include "esp_execution/support/basic_sender.hpp"
#include "esp_execution/support/completion_scheduler.hpp"
#include "esp_execution/support/completion_signatures.hpp"
#include "esp_execution/support/environment.hpp"
#include "esp_execution/support/meta.hpp"
#include "esp_execution/support/sender_adaptor.hpp"

namespace esp::execution {
namespace detail {

template <class Result> consteval auto continuation_result_signature() {
    if constexpr (std::is_void_v<Result>) {
        return std::type_identity<set_value_t()>{};
    } else {
        return std::type_identity<set_value_t(
            std::conditional_t<std::is_const_v<Result>, Result&&, Result>)>{};
    }
}

template <class Result>
using continuation_result_signature_t =
    typename decltype(continuation_result_signature<Result>())::type;

template <class Sender, class SelectedTag, class Callable, class... Env>
concept continuation_for =
    sender_in<Sender, Env...> &&
    support::all_selected_completion_signatures_satisfy_v<
        completion_signatures_of_t<Sender, Env...>, SelectedTag,
        []<class... Arguments> { return std::invocable<Callable&&, Arguments...>; }>;

template <class Callable, class Rcvr, class... Arguments>
concept continuation_completable =
    std::invocable<Callable&&, Arguments...> &&
    (std::is_nothrow_invocable_v<Callable&&, Arguments...> ||
     std::invocable<set_error_t, Rcvr, std::exception_ptr>) &&
    [] {
        using result_t = std::invoke_result_t<Callable&&, Arguments...>;
        if constexpr (std::is_void_v<result_t>) {
            return std::invocable<set_value_t, Rcvr>;
        } else {
            return std::invocable<set_value_t, Rcvr, result_t>;
        }
    }();

template <class SelectedTag> struct continuation_adaptor {
    constexpr auto operator()(sender auto&& source, support::movable_value auto&& callable) const
        noexcept(
            std::is_nothrow_constructible_v<std::decay_t<decltype(source)>, decltype(source)> &&
            std::is_nothrow_constructible_v<std::decay_t<decltype(callable)>, decltype(callable)>) {
        return support::make_sender(*this, std::forward<decltype(callable)>(callable),
                                    std::forward<decltype(source)>(source));
    }

    constexpr auto operator()(support::movable_value auto&& callable) const noexcept(
        std::is_nothrow_constructible_v<std::decay_t<decltype(callable)>, decltype(callable)>) {
        return support::sender_adaptor_binding{
            std::bind_back(*this, std::forward<decltype(callable)>(callable))};
    }
};

} // namespace detail

template <class SelectedTag, class Sndr, class... Env>
struct support::completion_signatures_for_impl<detail::continuation_adaptor<SelectedTag>, Sndr,
                                               Env...> {
    static consteval auto get() {
        using child_t = support::child_type<Sndr>;
        using callable_t = std::remove_cvref_t<support::data_of_t<Sndr>>;
        if constexpr (sizeof...(Env) == 0 && dependent_sender<child_t>) {
            throw dependent_sender_error{};
        } else if constexpr (execution::detail::continuation_for<child_t, SelectedTag, callable_t,
                                                                 support::fwd_env_of_t<Env>...>) {
            return support::map_completion_signatures_t<
                completion_signatures_of_t<child_t, support::fwd_env_of_t<Env>...>,
                []<class Tag, class... Arguments> {
                    if constexpr (std::same_as<Tag, SelectedTag>) {
                        using result = execution::detail::continuation_result_signature_t<
                            std::invoke_result_t<callable_t&&, Arguments...>>;
                        using errors = std::conditional_t<
                            std::is_nothrow_invocable_v<callable_t&&, Arguments...>,
                            completion_signatures<>,
                            completion_signatures<set_error_t(std::exception_ptr)>>;
                        return std::type_identity<support::completion_signatures_cat_t<
                            completion_signatures<result>, errors>>{};
                    } else {
                        return std::type_identity<completion_signatures<Tag(Arguments...)>>{};
                    }
                }>{};
        } else {
            throw invalid_completion_signatures_error{};
        }
    }
};

template <class SelectedTag>
struct support::impls_for<detail::continuation_adaptor<SelectedTag>> : support::default_impls {
    static constexpr auto get_attrs = [](const auto& callable,
                                         const auto& child) noexcept -> decltype(auto) {
        using callable_t = std::remove_cvref_t<decltype(callable)>;
        using child_t = std::remove_cvref_t<decltype(child)>;
        constexpr bool can_throw = [] {
            if constexpr (!sender_in<child_t>) {
                return true;
            } else if constexpr (!support::all_selected_completion_signatures_satisfy_v<
                                     completion_signatures_of_t<child_t>, SelectedTag,
                                     []<class... Arguments> {
                                         return std::is_nothrow_invocable_v<callable_t&&,
                                                                            Arguments...>;
                                     }>) {
                return true;
            } else if constexpr (sender_in<const child_t&>) {
                return !support::all_selected_completion_signatures_satisfy_v<
                    completion_signatures_of_t<const child_t&>, SelectedTag,
                    []<class... Arguments> {
                        return std::is_nothrow_invocable_v<callable_t&&, Arguments...>;
                    }>;
            } else {
                return false;
            }
        }();
        if constexpr (std::same_as<SelectedTag, set_value_t>) {
            if constexpr (can_throw) {
                return support::hide_completion_scheduler_attributes<set_error_t>(child);
            } else {
                return support::fwd_env_of(child);
            }
        } else if constexpr (can_throw) {
            return support::hide_completion_scheduler_attributes<set_value_t, set_error_t,
                                                                 SelectedTag>(child);
        } else {
            // Recovering a terminal channel can produce a value on another resource.
            return support::hide_completion_scheduler_attributes<set_value_t, SelectedTag>(child);
        }
    };

    static constexpr auto complete =
        []<class Index, class Callable, class Rcvr, class Tag, class... Arguments>(
            Index, Callable& callable, Rcvr& rcvr, Tag, Arguments&&... arguments) noexcept -> void
        requires((std::same_as<Tag, SelectedTag> &&
                  execution::detail::continuation_completable<Callable, Rcvr, Arguments...>) ||
                 (!std::same_as<Tag, SelectedTag> &&
                  std::invocable<decltype(support::default_impls::complete), Index, Callable&,
                                 Rcvr&, Tag, Arguments...>))
    {
        if constexpr (std::same_as<Tag, SelectedTag>) {
            constexpr bool nothrow = std::is_nothrow_invocable_v<Callable&&, Arguments...>;
            auto invoke = [&]() noexcept(nothrow) {
                if constexpr (std::is_void_v<std::invoke_result_t<Callable&&, Arguments...>>) {
                    std::invoke(std::move(callable), std::forward<Arguments>(arguments)...);
                    execution::set_value(std::move(rcvr));
                } else {
                    execution::set_value(
                        std::move(rcvr),
                        std::invoke(std::move(callable), std::forward<Arguments>(arguments)...));
                }
            };
            if constexpr (nothrow) {
                invoke();
            } else {
                try {
                    invoke();
                } catch (...) {
                    execution::set_error(std::move(rcvr), std::current_exception());
                }
            }
        } else {
            support::default_impls::complete(Index{}, callable, rcvr, Tag{},
                                             std::forward<Arguments>(arguments)...);
        }
    };
};

// C++26 [exec.then]: continuation adaptors for the value, error, and stopped channels.
using then_t = detail::continuation_adaptor<set_value_t>;
using upon_error_t = detail::continuation_adaptor<set_error_t>;
using upon_stopped_t = detail::continuation_adaptor<set_stopped_t>;

inline constexpr then_t then{};
inline constexpr upon_error_t upon_error{};
inline constexpr upon_stopped_t upon_stopped{};

} // namespace esp::execution
