// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <concepts>
#include <exception>
#include <type_traits>

namespace esp::execution {

struct set_value_t;
struct set_error_t;
struct set_stopped_t;

template <class... Signatures> struct completion_signatures {};

// C++26 [exec.getcomplsigs] (P3557R3): thrown during constant evaluation when
// a dependent sender is queried without an environment.
struct dependent_sender_error : std::exception {
    constexpr const char* what() const noexcept override {
        return "dependent sender requires an environment to determine completion signatures";
    }
};

struct invalid_completion_signatures_error : std::exception {
    constexpr const char* what() const noexcept override {
        return "sender has no valid completion signatures in this environment";
    }
};

namespace detail {

template <class Type>
concept valid_completion_argument = std::is_object_v<Type> || std::is_reference_v<Type>;

template <class Signature> inline constexpr bool is_completion_signature = false;

template <class... Values>
inline constexpr bool is_completion_signature<set_value_t(Values...)> =
    (valid_completion_argument<Values> && ...);

template <class Error>
inline constexpr bool is_completion_signature<set_error_t(Error)> =
    valid_completion_argument<Error>;

template <> inline constexpr bool is_completion_signature<set_stopped_t()> = true;

template <class Type> inline constexpr bool is_completion_signatures = false;

template <class... Signatures>
inline constexpr bool is_completion_signatures<completion_signatures<Signatures...>> =
    (is_completion_signature<Signatures> && ...);

template <class Type>
concept valid_completion_signatures = is_completion_signatures<std::remove_cvref_t<Type>>;

} // namespace detail

// C++26 [exec.getcomplsigs] (P3557R3): consteval completion signature query.
// Supports static consteval get_completion_signatures<Sndr, Env...>() and
// non-template Sndr::completion_signatures.
template <class Sender, class... Env>
    requires(sizeof...(Env) <= 1) && (std::destructible<Env> && ...)
consteval auto get_completion_signatures() {
    using raw_sender = std::remove_cvref_t<Sender>;
    if constexpr (requires { raw_sender::template get_completion_signatures<Sender, Env...>(); }) {
        using result_t = decltype(raw_sender::template get_completion_signatures<Sender, Env...>());
        if constexpr (detail::valid_completion_signatures<result_t>) {
            return raw_sender::template get_completion_signatures<Sender, Env...>();
        } else {
            (void)raw_sender::template get_completion_signatures<Sender, Env...>();
            throw invalid_completion_signatures_error{};
        }
    } else if constexpr (sizeof...(Env) == 1 &&
                         requires { raw_sender::template get_completion_signatures<Sender>(); }) {
        using result_t = decltype(raw_sender::template get_completion_signatures<Sender>());
        if constexpr (detail::valid_completion_signatures<result_t>) {
            return raw_sender::template get_completion_signatures<Sender>();
        } else {
            (void)raw_sender::template get_completion_signatures<Sender>();
            throw invalid_completion_signatures_error{};
        }
    } else if constexpr (requires { raw_sender::get_completion_signatures(); }) {
        using result_t = decltype(raw_sender::get_completion_signatures());
        if constexpr (detail::valid_completion_signatures<result_t>) {
            return raw_sender::get_completion_signatures();
        } else {
            (void)raw_sender::get_completion_signatures();
            throw invalid_completion_signatures_error{};
        }
    } else if constexpr (requires { typename raw_sender::completion_signatures; }) {
        if constexpr (detail::is_completion_signatures<
                          typename raw_sender::completion_signatures>) {
            return typename raw_sender::completion_signatures{};
        } else {
            throw invalid_completion_signatures_error{};
        }
    } else if constexpr (sizeof...(Env) == 0) {
        throw dependent_sender_error{};
    } else {
        throw invalid_completion_signatures_error{};
    }
}

namespace detail {

template <class Sender, class... Env>
consteval auto check_completion_signatures() noexcept -> bool {
    try {
        (void)execution::get_completion_signatures<Sender, Env...>();
        return true;
    } catch (...) {
        return false;
    }
}

template <class Sender, class... Env>
concept has_valid_completion_signatures =
    (sizeof...(Env) <= 1) && (std::destructible<Env> && ...) &&
    check_completion_signatures<Sender, Env...>();

} // namespace detail

template <class Sender, class... Env>
    requires(sizeof...(Env) <= 1) && (std::destructible<Env> && ...) &&
                detail::has_valid_completion_signatures<Sender, Env...>
using completion_signatures_of_t = decltype(execution::get_completion_signatures<Sender, Env...>());

} // namespace esp::execution
