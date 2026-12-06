// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <concepts>
#include <type_traits>
#include <utility>

#include "esp_execution/environment.hpp"

namespace esp::execution::support {

namespace detail {

template <class Query> consteval auto is_forwarding_query_type() noexcept -> bool {
    using bare_query = std::remove_cvref_t<Query>;
    if constexpr (requires {
                      {
                          bare_query::query(execution::forwarding_query)
                      } noexcept -> std::same_as<bool>;
                      typename std::bool_constant<bare_query::query(execution::forwarding_query)>;
                  }) {
        return bare_query::query(execution::forwarding_query);
    } else if constexpr (std::default_initializable<bare_query> && requires {
                             typename std::bool_constant<execution::forwarding_query(bare_query{})>;
                         }) {
        return execution::forwarding_query(bare_query{});
    } else if constexpr (!requires(const bare_query& q) { q.query(execution::forwarding_query); } &&
                         std::derived_from<bare_query, execution::forwarding_query_t>) {
        return true;
    } else {
        return false;
    }
}

} // namespace detail

template <class Query>
concept forwarding_query_type = detail::is_forwarding_query_type<Query>();

template <class Env, class Query, class... Args>
concept forwarding_queryable_with =
    forwarding_query_type<Query> &&
    requires(const std::remove_reference_t<Env>& env, Query&& query, Args&&... args) {
        env.query(std::forward<Query>(query), std::forward<Args>(args)...);
    };

// P2300R10 [exec.snd.expos] FWD-ENV(env): forwards only queries with
// forwarding_query(q) == true, preserving reference-valued environments.
template <class Env> struct forwarding_env {
    Env upstream;

    template <class Query, class... Args>
        requires forwarding_queryable_with<Env, Query, Args...>
    constexpr decltype(auto) query(Query&& q, Args&&... args) const
        noexcept(noexcept(std::as_const(upstream).query(std::forward<Query>(q),
                                                        std::forward<Args>(args)...))) {
        return std::as_const(upstream).query(std::forward<Query>(q), std::forward<Args>(args)...);
    }
};

template <class Env> inline constexpr bool is_forwarding_env_v = false;
template <class Env> inline constexpr bool is_forwarding_env_v<forwarding_env<Env>> = true;

namespace detail {

template <class Env> consteval auto fwd_env_type_for() noexcept {
    using bare_env = std::remove_cvref_t<Env>;
    if constexpr (std::same_as<bare_env, empty_env>) {
        return std::type_identity<empty_env>{};
    } else if constexpr (is_forwarding_env_v<bare_env>) {
        if constexpr (std::is_lvalue_reference_v<Env>) {
            return std::type_identity<const bare_env&>{};
        } else {
            return std::type_identity<Env>{};
        }
    } else {
        return std::type_identity<forwarding_env<Env>>{};
    }
}

template <class Env>
concept fwd_env_constructible =
    std::same_as<std::remove_cvref_t<Env>, empty_env> || std::is_lvalue_reference_v<Env> ||
    std::constructible_from<std::remove_cvref_t<Env>, Env>;

template <class Env> consteval auto fwd_env_nothrow() noexcept -> bool {
    using bare_env = std::remove_cvref_t<Env>;
    if constexpr (std::same_as<bare_env, empty_env> || std::is_lvalue_reference_v<Env>) {
        return true;
    } else {
        return std::is_nothrow_constructible_v<bare_env, Env>;
    }
}

} // namespace detail

template <class Env> using fwd_env_of_t = typename decltype(detail::fwd_env_type_for<Env>())::type;

template <detail::fwd_env_constructible Env>
constexpr auto fwd_env(Env&& env) noexcept(detail::fwd_env_nothrow<Env>()) -> std::conditional_t<
    std::is_lvalue_reference_v<Env> || std::same_as<std::remove_cvref_t<Env>, empty_env>,
    fwd_env_of_t<Env>,
    std::conditional_t<is_forwarding_env_v<std::remove_cvref_t<Env>>, std::remove_cvref_t<Env>,
                       forwarding_env<std::remove_reference_t<Env>>>> {
    using bare_env = std::remove_cvref_t<Env>;
    if constexpr (std::same_as<bare_env, empty_env>) {
        return empty_env{};
    } else if constexpr (is_forwarding_env_v<bare_env>) {
        if constexpr (std::is_lvalue_reference_v<Env>) {
            return std::as_const(env);
        } else {
            return bare_env(std::forward<Env>(env));
        }
    } else {
        return forwarding_env<Env>{std::forward<Env>(env)};
    }
}

constexpr auto fwd_env_of(const auto& source) noexcept -> fwd_env_of_t<env_of_t<decltype(source)>>
    requires std::invocable<get_env_t, decltype(source)>
{
    using env_t = env_of_t<decltype(source)>;
    using bare_env = std::remove_cvref_t<env_t>;
    if constexpr (std::same_as<bare_env, empty_env>) {
        return empty_env{};
    } else if constexpr (is_forwarding_env_v<bare_env>) {
        if constexpr (std::is_lvalue_reference_v<env_t>) {
            return std::as_const(execution::get_env(source));
        } else {
            return execution::get_env(source);
        }
    } else {
        return fwd_env_of_t<env_t>{execution::get_env(source)};
    }
}

} // namespace esp::execution::support
