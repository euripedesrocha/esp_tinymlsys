// SPDX-FileCopyrightText: 2026 Euripedes Rocha
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <type_traits>
#include <utility>

#include "esp_execution/support/allocator.hpp"

namespace esp::execution {

struct empty_env {};

// C++26 [exec.prop] (P3325R5): single (QueryTag, ValueType) queryable property.
template <class QueryTag, class ValueType> struct prop {
    [[no_unique_address]] QueryTag query_;
    ValueType value_;

    constexpr auto query(const std::same_as<QueryTag> auto&) const noexcept -> const ValueType& {
        return value_;
    }
};

template <class QueryTag, class ValueType>
prop(QueryTag, ValueType) -> prop<QueryTag, std::unwrap_reference_t<ValueType>>;

namespace detail {

template <std::size_t Index, class Env> struct env_element {
    Env value;
};

// Guard [[no_unique_address]] with is_move_constructible_v for GCC 16
// guaranteed copy elision into empty immovable members.
template <std::size_t Index, class Env>
    requires(std::is_empty_v<Env> && std::is_move_constructible_v<Env>)
struct env_element<Index, Env> {
    [[no_unique_address]] Env value;
};

template <class Env, class Query, class... Args>
concept env_queryable_with =
    requires(const std::remove_reference_t<Env>& e, Query&& q, Args&&... args) {
        e.query(std::forward<Query>(q), std::forward<Args>(args)...);
    };

template <class Env, class Query, class... Args>
concept nothrow_env_queryable_with =
    requires(const std::remove_reference_t<Env>& e, Query&& q, Args&&... args) {
        { e.query(std::forward<Query>(q), std::forward<Args>(args)...) } noexcept;
    };

template <class Indices, class... Envs> struct env_storage;

template <std::size_t... Indices, class... Envs>
struct env_storage<std::index_sequence<Indices...>, Envs...> : env_element<Indices, Envs>... {
    template <class Query, class... Args>
    static consteval auto first_matching_index() noexcept -> std::size_t {
        constexpr std::array<bool, sizeof...(Envs)> matches{
            env_queryable_with<Envs, Query, Args...>...};
        return static_cast<std::size_t>(std::ranges::find(matches, true) - matches.begin());
    }

    template <class Query, class... Args>
        requires(env_queryable_with<Envs, Query, Args...> || ...)
    constexpr decltype(auto) query(Query&& q, Args&&... args) const
        noexcept(nothrow_env_queryable_with<Envs...[first_matching_index<Query, Args...>()], Query,
                                            Args...>) {
        constexpr std::size_t match = first_matching_index<Query, Args...>();
        return std::as_const(static_cast<const env_element<match, Envs...[match]>&>(*this).value)
            .query(std::forward<Query>(q), std::forward<Args>(args)...);
    }
};

} // namespace detail

// C++26 [exec.env] (P3325R5): left-to-right queryable environment composition.
template <std::destructible... Envs>
struct env : detail::env_storage<std::index_sequence_for<Envs...>, Envs...> {};

template <class... Envs> env(Envs...) -> env<std::unwrap_reference_t<Envs>...>;

namespace detail {

template <class Query, class Tag>
concept has_forwarding_query_member =
    requires(Query&& query, const Tag& tag) { std::forward<Query>(query).query(tag); };

template <class Query, class Tag>
concept valid_forwarding_query_member = requires(Query&& query, const Tag& tag) {
    { std::forward<Query>(query).query(tag) } noexcept -> std::same_as<bool>;
};

// forwarding_query falls back only when no member exists. A present
// customization must be noexcept and return bool.
template <class Query, class Tag>
concept forwarding_query_callable =
    (!has_forwarding_query_member<Query, Tag>) || valid_forwarding_query_member<Query, Tag>;

} // namespace detail

// P2300R10 [exec.fwd.env]: asks whether a query should be forwarded through adaptors.
struct forwarding_query_t {
    constexpr auto
    operator()(detail::forwarding_query_callable<forwarding_query_t> auto&& query) const noexcept
        -> bool {
        if constexpr (detail::has_forwarding_query_member<decltype(query), forwarding_query_t>) {
            return std::forward<decltype(query)>(query).query(*this);
        } else if constexpr (std::derived_from<std::remove_cvref_t<decltype(query)>,
                                               forwarding_query_t>) {
            return true;
        } else {
            return false;
        }
    }
};

inline constexpr forwarding_query_t forwarding_query{};

namespace detail {

template <class Env, class Tag>
concept queryable_with = requires(const Env& env, Tag& tag) { env.query(tag); };

// get_env falls back only when no member exists. A present customization must
// be noexcept and return a destructible environment.
template <class Object>
concept has_get_env_member =
    requires(const std::remove_cvref_t<Object>& object) { object.get_env(); };

template <class Object>
concept valid_get_env_member = requires(const std::remove_cvref_t<Object>& object) {
    { object.get_env() } noexcept;
    requires std::destructible<decltype(object.get_env())>;
};

template <class Object>
concept get_env_callable = (!has_get_env_member<Object>) || valid_get_env_member<Object>;

} // namespace detail

struct get_env_t {
    constexpr decltype(auto)
    operator()(const detail::get_env_callable auto& object) const noexcept {
        if constexpr (detail::has_get_env_member<decltype(object)>) {
            return object.get_env();
        } else {
            return empty_env{};
        }
    }
};

inline constexpr get_env_t get_env{};

template <class Object>
using env_of_t = decltype(get_env(std::declval<const std::remove_cvref_t<Object>&>()));

namespace detail {

template <class Env, class Tag>
concept allocator_provider = requires(const std::remove_reference_t<Env>& env, const Tag& tag) {
    { auto(env.query(tag)) } noexcept -> support::simple_allocator;
};

} // namespace detail

// C++26 [exec.get.allocator]: asks a queryable object for its associated allocator.
struct get_allocator_t {
    constexpr auto query(forwarding_query_t) const noexcept -> bool { return true; }

    constexpr auto
    operator()(const detail::allocator_provider<get_allocator_t> auto& env) const noexcept {
        return auto(env.query(*this));
    }
};

inline constexpr get_allocator_t get_allocator{};

} // namespace esp::execution
