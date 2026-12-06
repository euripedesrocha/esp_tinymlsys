// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <concepts>
#include <expected>
#include <type_traits>
#include <utility>

#include "esp_execution/completion.hpp"
#include "esp_execution/concepts.hpp"
#include "esp_execution/environment.hpp"
#include "esp_execution/just.hpp"
#include "esp_execution/sender_adaptor.hpp"
#include "esp_execution/support/basic_sender.hpp"
#include "esp_execution/support/completion_scheduler.hpp"
#include "esp_execution/support/completion_signatures.hpp"
#include "esp_execution/support/environment.hpp"
#include "esp_execution/support/meta.hpp"
#include "esp_execution/value_types.hpp"

namespace esp::execution::ext {
namespace detail::expected {

template <class Type> inline constexpr bool is_expected_v = false;

template <class Value, class Error>
inline constexpr bool is_expected_v<std::expected<Value, Error>> = true;

template <class Type>
concept expected_value = is_expected_v<std::remove_cvref_t<Type>>;

template <class Type>
concept rvalue_expected = expected_value<Type> && !std::is_lvalue_reference_v<Type> &&
                          !std::is_const_v<std::remove_reference_t<Type>>;

template <class Value, class Error> consteval auto signatures_for() {
    if constexpr (std::is_void_v<Value>) {
        return std::type_identity<
            execution::completion_signatures<set_value_t(), set_error_t(Error)>>{};
    } else {
        return std::type_identity<execution::completion_signatures<
            set_value_t(std::conditional_t<std::is_const_v<Value>, Value&&, Value>),
            set_error_t(Error)>>{};
    }
}

template <class Value, class Error>
using signatures_for_t = decltype(signatures_for<Value, Error>())::type;

template <class... Arguments>
    requires(sizeof...(Arguments) == 1)
using unwrap_value_signatures_t =
    signatures_for_t<typename std::remove_cvref_t<Arguments...[0]>::value_type,
                     typename std::remove_cvref_t<Arguments...[0]>::error_type>;

template <class Sender, class... Env>
concept unwrap_compatible =
    sender_in<Sender, Env...> &&
    execution::support::all_selected_completion_signatures_satisfy_v<
        completion_signatures_of_t<Sender, Env...>, set_value_t, []<class... Arguments> {
            return (sizeof...(Arguments) == 1) && (rvalue_expected<Arguments> && ...);
        }>;

template <class Rcvr, class Expected>
concept unwrap_completable =
    rvalue_expected<Expected> &&
    std::invocable<set_error_t, Rcvr, decltype(std::declval<Expected>().error())> && [] {
        using value_t = typename std::remove_cvref_t<Expected>::value_type;
        if constexpr (std::is_void_v<value_t>) {
            return std::invocable<set_value_t, Rcvr>;
        } else {
            return std::invocable<set_value_t, Rcvr, decltype(*std::declval<Expected>())>;
        }
    }();

} // namespace detail::expected

// Lift a std::expected<T, E> value or sender into typed P2300 value/error channels.
struct from_expected_t : execution::sender_adaptor_closure<from_expected_t> {
    constexpr auto operator()(detail::expected::expected_value auto&& result) const noexcept(
        std::is_nothrow_constructible_v<std::decay_t<decltype(result)>, decltype(result)> &&
        std::is_nothrow_move_constructible_v<std::decay_t<decltype(result)>>)
        requires execution::support::movable_value<decltype(result)>
    {
        return (*this)(execution::just(std::forward<decltype(result)>(result)));
    }

    constexpr auto operator()(execution::sender auto&& source) const noexcept(
        std::is_nothrow_constructible_v<std::decay_t<decltype(source)>, decltype(source)>) {
        return execution::support::make_sender(*this, execution::support::empty_data{},
                                               std::forward<decltype(source)>(source));
    }

    constexpr auto operator()() const noexcept -> from_expected_t { return {}; }
};

inline constexpr from_expected_t from_expected{};

} // namespace esp::execution::ext

namespace esp::execution {

template <class Sndr, class... Env>
struct support::completion_signatures_for_impl<ext::from_expected_t, Sndr, Env...> {
    static consteval auto get() {
        using child_t = support::child_type<Sndr>;
        if constexpr (sizeof...(Env) == 0 && dependent_sender<child_t>) {
            throw dependent_sender_error{};
        } else if constexpr (ext::detail::expected::unwrap_compatible<
                                 child_t, support::fwd_env_of_t<Env>...>) {
            using child_sigs = completion_signatures_of_t<child_t, support::fwd_env_of_t<Env>...>;
            return transform_completion_signatures<
                child_sigs, completion_signatures<>,
                ext::detail::expected::unwrap_value_signatures_t>{};
        } else {
            throw invalid_completion_signatures_error{};
        }
    }
};

template <> struct support::impls_for<ext::from_expected_t> : support::default_impls {
    static constexpr auto get_attrs = [](const auto&,
                                         const auto& child) noexcept -> decltype(auto) {
        // An unexpected value redirects to set_error on the value completion scheduler.
        return support::hide_completion_scheduler_attributes<set_error_t>(child);
    };

    static constexpr auto complete =
        []<class Index, class Rcvr, class Tag, class... Args>(Index, auto& state, Rcvr& rcvr, Tag,
                                                              Args&&... args) noexcept -> void
        requires((std::same_as<Tag, set_value_t> && sizeof...(Args) == 1 &&
                  (ext::detail::expected::unwrap_completable<Rcvr, Args> && ...)) ||
                 (!std::same_as<Tag, set_value_t> &&
                  std::invocable<decltype(support::default_impls::complete), Index, decltype(state),
                                 Rcvr&, Tag, Args...>))
    {
        if constexpr (std::same_as<Tag, set_value_t>) {
            auto unwrap = [&rcvr](auto&& result) noexcept {
                using expected_type = std::remove_cvref_t<decltype(result)>;
                if (result.has_value()) {
                    if constexpr (std::is_void_v<typename expected_type::value_type>) {
                        execution::set_value(std::move(rcvr));
                    } else {
                        execution::set_value(std::move(rcvr),
                                             *std::forward<decltype(result)>(result));
                    }
                } else {
                    execution::set_error(std::move(rcvr),
                                         std::forward<decltype(result)>(result).error());
                }
            };
            unwrap(std::forward<Args>(args)...);
        } else {
            support::default_impls::complete(Index{}, state, rcvr, Tag{},
                                             std::forward<Args>(args)...);
        }
    };
};

} // namespace esp::execution
